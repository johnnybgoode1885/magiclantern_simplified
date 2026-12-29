# Magic Lantern on the Canon EOS 5D Mark IV

This fork targets **Canon firmware 1.3.3**. It adds RAW recording, tools
for Canon movies, in-camera photo processing and USB camera control.
The port is experimental. Use the [setup guide](README.md) to get started
and the [changelog](../../CHANGELOG.md) to check what has been tested.

## Find a feature

| I want to… | Go to |
| --- | --- |
| Choose a recording format | [RAW sizes and frame rates](#raw-video-sizes-and-frame-rates) · [Canon movie sizes](#canon-movies) |
| Record a take | [Pre-record and triggers](#before-you-press-record) · [Sound and exposure](#during-a-take) · [Review and verify](#after-a-take) |
| Make a photograph | [Night Sight and HDR+](#stills-and-burst-photography) · [Lightning](#catch-a-brief-event) · [Creative modes](#turn-a-raw-clip-into-a-photo) |
| Change the look | [Film stocks and LUTs](#film-simulation-and-darkroom) · [Film motion and VHS](#film-motion-and-vhs) · [Develop a CR2](#darkroom) |
| Set up a shot | [Focus](#focus-and-lens-tools) · [LCD aids](#framing-and-lcd-aids) · [Exposure](#exposure-and-long-exposures) · [Timelapse](#brackets-and-timelapses) |
| Work from a computer | [Control panel](#usb-and-desktop) · [USB recording](#record-to-a-computer) · [MCP](#mcp-camera-control) · [File tools](#work-with-saved-files) |
| Find a missing menu item | [Menus and modules](#menus-and-maintenance) · [Build-dependent formats](#build-dependent-formats) |

**Where to look on the camera.** In the Canon-style menu, open **RAW →
Movie rec quality** to compare Canon and RAW formats. The page shows codec,
bit depth, size, destination, frame rate, compression, crop factor, aspect
ratio and estimated bandwidth. In the classic ML menu, look under **Movie →
RAW video** for recorder settings. Available choices depend on the video
system, camera mode and loaded modules.

## RAW video sizes and frame rates

Enable **mlv_lite**. Canon’s movie setting selects the sensor readout.
**Resolution** shows what goes into the MLV, Magic Lantern’s RAW video file.
**Crop factor** tells you how much of the scene you’ll see.

For example, there are two ways to save **1920 × 1080**. Choose 1080p25
for lossless compression and optional sound. Choose 4K25 for a tighter
center crop alongside a Canon movie.

### From Canon 1080p25

| Saved size | Framing | Recording |
| --- | --- | --- |
| 2232 × 1261 | Largest lossless frame, default | 25 fps |
| 2232 × 936 | Wide cinema crop | 25 fps |
| 1920 × 1080 | Full HD | 25 fps |
| 1280 × 720 | HD | 25 fps |
| 1824 × 774 | Fixed uncompressed frame | 25 or 12.5 fps |

The first four sizes use lossless JPEG compression (**LJ92**). Choose
**14-bit** to preserve the full sample precision. **12-bit** and experimental
**10-bit** reduce precision before compression. These modes record RAW alone.

The **16-bit** uncompressed option always saves 1824 × 774. Choose
**Canon video → 16-bit + Canon** to record a Canon movie at the same time.

### From Canon 4K25

All six sizes save **packed 12-bit RAW at 25 or 12.5 fps** alongside a
Canon movie. Smaller sizes crop the center of the same 4K sensor readout.

| Saved size | Framing |
| --- | --- |
| 4104 × 2166 | Entire 4K RAW readout |
| 4096 × 2160 | DCI 4K |
| 2560 × 1440 | QHD |
| 2064 × 2160 | Stripe, the width of one Canon encoder stripe |
| 1920 × 1080 | Full HD |
| 1280 × 720 | HD |

At **12.5 fps**, the recorder keeps every other RAW frame from a 25p
source. The listed rates are targets. Card speed, scene detail and
available memory affect how long you can record without losing frames.

### Two-card and high-speed RAW

Turn ordinary RAW video off before using either of these silent modes.

| Movie menu | Saved size | Format | Frame rate |
| --- | --- | --- | --- |
| [Two-card RAW](../../modules/raw_video/mlv_lite/two_card/README.rst) | 2304 × 1296 | Uncompressed 14-bit | 25 fps |
| [High speed RAW clip](../../modules/hfr_clip/README.rst) | 2256 × 764 | 14-bit | 100 or 119.88 fps |

- **Two-card RAW** uses Canon 4K25 input. Turn off RAW overlays and Movie
  Servo AF and set photo quality to RAW only. CF and SD hold different
  parts of the same take. Keep both sets and join them on the computer.
- **High speed RAW clip** uses Canon High Frame Rate. It buffers up to
  1.4 seconds, then writes an MLV. Choose RAW-only photo quality for the
  longest burst. Stretch the image vertically by 1.67× in post.
  The [changelog](../../CHANGELOG.md) lists 119.88 fps as untested.

[Recording guide](README.md#raw-recording) · [Back to feature index](#find-a-feature)

## Recording tools

### Before you press Record

- **RAW standby** prepares the lossless recorder while Live View is idle.
  **Card warm-up** can prewrite data before the first frame. This can
  reduce stalls but delay the start of a take.
- **RAW card** chooses where the file goes. **Write while recording**,
  **Frame buffers**, **Extra RAW buffer** and **Spare memory** control how
  frames wait for the card. **Adaptive writes** changes write size as the
  queue fills. RAW-only photo quality frees more memory than RAW+JPEG.
- **Pre-record** keeps the most recent 8, 16 or 32 frames. Auto can retain
  up to 96 silent frames or 64 with sound. Press REC to arm, again to
  save and again to stop. Arming expires after 60 seconds.
- **Pre trigger** can save the buffered event on motion, focus return
  or lightning. For a short burst you can inspect before saving, see
  [Pre-capture](#catch-a-brief-event).

### During a take

- **RAW histogram** offers an RGB histogram, exposure guides including
  the 0.1% option, waveform, preview, RGB parade, code bands and three spot
  positions. Wide zebra, Wide color and Wide peak use sampled data and
  can miss small details. [LCD aids](#framing-and-lcd-aids) use a different image.
- **Sound** records 48 kHz PCM with 1080p lossless RAW. Mono is the default.
  Experimental stereo needs a stereo microphone. Restart the camera before
  switching from a mono take to stereo.
- **Audio monitor** shows mono or left/right levels with a three-second
  peak hold. Check the take peak, longest quiet stretch and sample coverage.
- **Slate and markers** store scene, shot and take numbers. Assign RATE
  or SET to mark up to 64 moments. Flag a keeper with **Good take**.
- **Take controls** can stop after 5 seconds to 10 minutes or after 1, 3
  or 10 lost frames. **Time left** estimates remaining card time.
  **Log settings** records exposure and mode changes.

### After a take

**FHD review** opens the last take or scans folders for compatible
1080p lossless clips. Preview a thumbnail, step through frames, seek or
replay every first, second, fourth or eighth frame. Choose green or color,
adjust preview exposure and white balance, or try Mono grain, Warm and
Cool. These choices leave the clip unchanged. Playback is silent and
excludes 4K. Plain 16-bit review is limited to the last chunk.

**Take controls** report frame loss, write speed, clip rate and audio gaps.
**Clip timing** shows actual frame spacing and timing alerts. **Lens timeline**
logs zoom and focus reports for [CSV export](../../tools/5D4_TOOLS.md#raw-lens-timeline).

For troubleshooting, **Verify RAW copy** and **Verify LJ92** check captured
samples. Test capture or compression in RAM, profile encoder batches and
review Huffman table advice. **LJ next take** can suggest a lower precision
for a future clip. It leaves the current take unchanged.

[Playback controls](README.md#playback-and-shooting-controls) · [RAW benchmarks](../../tools/5D4_RAWBENCH.md) · [Back to feature index](#find-a-feature)

## Canon movies

### Choose a Canon format

**Movie rec quality** brings together MOV, MP4, High Frame Rate and the
available ALL-I, IPB and Motion JPEG options. Canon’s video system and
24.00p setting determine the rates shown. You can choose a movie card
separately from the photo card or [send a movie over USB](#record-to-a-computer).

| Codec | Output sizes |
| --- | --- |
| Full HD H.264 | 1920 × 1080 in a standard source build |
| Motion JPEG, 4096 wide | 4096 × 2160, 4096 × 2048, 4096 × 1744, 4096 × 1712 |
| Motion JPEG, 3840 wide | 3840 × 2160, 3840 × 2048, 3840 × 1744, 3840 × 1712 |

**4096 × 2160** is Canon’s original 4K size. The extra Motion JPEG sizes
are centered crops. The [test notes](mjpeg_heights.h) report camera
recordings at 4096 × 1712 and, with a test kit, 3840 × 2160. Other custom
combinations have simulator coverage only.

### Control a Canon recording

- **Canon HDR movie** uses Full HD IPB Standard at 25 or 29.97 fps.
  Turn off Highlight Tone Priority and Canon Log first.
- The **[Long movies](../../modules/long_mov/README.rst)** module continues past 29:59
  by starting a new file every 1, 10 or 29 minutes. Only short 1080p25
  tests are documented. High Frame Rate retains its own time limit.
- **[Sharpening](../../modules/mv_sharp/README.rst)** can disable Canon’s
  movie sharpening beyond the minimum Picture Style setting.
- **[Shutter planner](../../modules/mfconf/README.rst)** calculates shutter
  angle and checks 50 or 60 Hz lighting. Angle lock follows rate changes
  before recording, rounded to the nearest third stop.
- **Cine EI** compares exposure ratings in the 1080p25 preview without
  changing recorded exposure.
- **Canon REC monitor** shows file rate, buffer use and remaining card
  time. Set a buffer alert and inspect the last clip after stopping.

[Film motion and VHS](#film-motion-and-vhs) · [Back to feature index](#find-a-feature)

## Stills and burst photography

### Night Sight and HDR+

Use **Shoot → HDR+ / Night Sight** with the **silent** module. Choose
2–100 shots and use a tripod. How you merge the shots depends on the
shutter you select.

| Shutter | Camera setup | What you keep |
| --- | --- | --- |
| Electronic | 4K25 movie Live View, fixed ISO, 1/25 s or faster | A whole-sensor RAW series for merging on the computer. Keep the MLV and any matching M00 together. |
| Mechanical | Photo M, full-size RAW, Live View off | The original CR2s. Merge in camera to a DNG or save a shot list for the computer. |

**Merge last burst** and **Merge pair** work with existing photos.
For a movie source, **RAW video → HDR+ output** can turn a buffered,
fixed-exposure 4K25 RAW12 take into a burst DNG or a second MLV at the
original cadence. This option is experimental.

[Night Sight setup and limits](../../modules/silent/burst/README.md) · [Merge on a computer](../../tools/camera_mcp/pc_merge/README.md)

### Catch a brief event

**Shoot → [Pre-capture](../../modules/storm/README.rst)** uses the **storm**
module to keep a rolling burst from idle 1080p25 Live View. Press SET or
let a sudden increase in light freeze it. Choose **Save burst** to write
the file or discard it. The [unpacker](../../modules/storm/unpack.py)
makes an MLV with the original timestamps.

### Turn a RAW clip into a photo

Load **longexp** and open **Shoot → [Creative modes](../../modules/longexp/README.rst)**.
Choose a starting point and duration in a 1080p lossless RAW clip.
**Make picture** writes a separate DNG.

| Look | What it does |
| --- | --- |
| Smooth motion, Light trails | Smooth moving subjects or trace moving lights. |
| Graduated ND | Balance sky and foreground with an adjustable horizon, edge and strength. |
| Time sweep, Slit-scan | Show different moments across the frame. Choose direction, slit width and position. |
| Clean plate, Lightning | Remove passers-by or combine frames containing flashes. |
| Double exposure | Blend the two newest clips. Overlay the last view to line up the second shot. |
| Focus stack | Keep sharp areas from a clip recorded while turning the focus ring. |

[Back to feature index](#find-a-feature)

## Film simulation and Darkroom

### Film stocks and LUTs

Install `ML/data/FILM.LUT` and `ML/NOTICE` with the module.
See [film credits and licenses](../../modules/filmlook/SOURCES.md).

Open **Overlay → Film simulation** with **filmlook** loaded. Choose a
look before recording. In 1× Live View, hold SET and turn the dial to
browse stocks. Tap SET to compare with Canon color.

| Engine | Choices |
| --- | --- |
| M-Film | 79 stocks, including color negative, slide, pushed and black-and-white looks |
| Sony inspired | 71 recipes with a remembered selection |
| Custom LUT | 12 built-in color tables and four slots for your own CUBE files |
| Color process | Trichrome and Technicolor-inspired processes |

Adjust film or camera white balance, strength, warmth, saturation, contrast,
expiry, haze, halation, grain and monochrome. Separate switches control
grain and halation in captured JPEGs.

**Photos and video** puts the look in Live View, JPEGs and Canon movies.
A CR2’s embedded preview and white balance tag can change. The RAW samples
stay intact. **LCD only** previews an approximation on the internal screen
and leaves saved files alone.

### Film motion and VHS

Choose **Motion** and adjust **Wear** for 8, 16 or 35 mm dust, scratches
and gate hairs, or VHS tracking faults and color smear. The effects appear
in Live View and the saved Canon 1080p movie. The 8 mm and VHS options
use 4:3 framing. VHS supplies its own color.

Available rates are 23.976, 24, 25 and 29.97p. The documented camera tests
cover 8 mm and VHS at 25 and 29.97p. Check **Status** for frames drawn
late. Motion excludes 4K, ML RAW and stills.

### Darkroom

In photo mode with Live View off, open **Shoot → Darkroom**. Select a
full-size CR2, copy the current look or choose another stock, then adjust
the effects independently. **Develop JPEG** saves a new 6720 × 4480 JPEG
for each version. The original CR2 stays intact. Camera validation is pending.

[Film simulation and Darkroom guide](../../modules/filmlook/README.rst) · [Back to feature index](#find-a-feature)

## Shooting aids

Many of the planning tools below come from **mfconf**, including tools
outside the Focus menu. Load it if those entries are missing.

### Focus and lens tools

- **MF Confirm** tracks sharpness as you turn the ring, even with a lens
  without electronic contacts. It uses Live View. The image source still
  needs camera validation.
- **Focus marks** store two reported distances. **Focus travel** and
  **Pull rehearsal** guide a timed move by hand. Build a **Focus sequence**
  of distances and times, then save or recall it with **Focus preset**.
- **Depth of field** shows near and far limits, hyperfocal distance and
  diffraction estimates. **Stack guide** plans overlapping distances.
  **Stack auto-next** advances the target. You move the lens yourself.
- **OVF focus log** tracks autofocus lock through the optical viewfinder.
  **Dot-Tune** changes the camera’s saved AF microadjustment. A full scan
  still needs camera validation.

[Manual focus and shutter angle guide](../../modules/mfconf/README.rst)

### Framing and LCD aids

**Photo grid** offers thirds, golden ratio and crosshair guides.
**Movie framing** marks aspect ratios such as 2.39:1. **Cropmark guides**
add safe areas and cinema guides. **Shutter angle** shows the current
angle in 1080p25 Live View.

For the following aids, enable **Global Draw** in idle 1080p25 movie
Live View on the internal LCD. Choose one **LCD aid** at a time.

| Goal | LCD aids |
| --- | --- |
| Check focus | Peaking, combined peaking and zebras, zoom at a selected point or on the left or right. Choose one of nine ML focus points independently of Canon AF. |
| Judge exposure and color | False color, luma or RGB zebras, histogram, waveform, vectorscope, RGB and YUV spot readings, gray balance. These measure the processed preview. |
| Preview an anamorphic lens | Desqueeze by 1.33×, 1.5×, 1.8× or 2×. Enlarge the inset or choose Full anam. |
| Match a previous frame | Freeze a reference with Replace ghost. Ghost blends the two views and Difference highlights changes. |
| Check the horizon | Level (test) reads roll and pitch when Canon’s level is active. The units still need verification. |

**Scene watch** tracks motion in a selected zone, overall brightness
changes and steady periods in Full HD or DCI 25p standby. It does not
start recording. For RAW clipping, see [monitoring during a take](#during-a-take).

### Exposure and long exposures

- **Expo** brings together ISO, shutter speed, aperture, white balance,
  Picture Style and Auto Lighting Optimizer. **Auto Exposure** follows
  adjustable shutter, aperture and ISO curves. Give the meter time to settle.
- **Exposure match** suggests shutter or ISO changes to match a reference.
  **Motion freeze** suggests a faster shutter and compensating ISO.
  **Shot continuity** shows which settings have changed since a saved shot.
- **ND exposure** calculates shutter time with a neutral-density filter.
  **ND by duration** works backward from the exposure time you want.
  **Canon Bulb Timer** sets the delay and duration for a long exposure.

### Brackets and timelapses

- **HDR range** plans between two shutter speeds. **HDR shot plan** lays
  out 3, 5 or 7 exposures. **HDR prompts** show the next target and
  **HDR next shutter** can set it on Q. Release the shutter yourself.
- **Photo sequence** counts shots. **Sequence cues** shows progress in
  Live View. **Series review** checks for missed steps and changed settings.
  **Burst monitor** estimates cadence and buffer use from Canon’s file counter.
- **Timelapse plan** estimates shot count and finished length. **Interval
  cues** prompt manual releases. Counter guard skips a cue when the
  previous file has yet to advance or the camera is busy.
- **Exposure ramp** plans start, middle and end targets. **Timelapse review**
  checks spacing and exposure changes. The [advanced intervalometer](../../modules/adv_int/README.rst)
  uses external triggering on this port. **Post Deflicker** meters saved
  full-size CR2s and writes exposure corrections to XMP files.

[Back to feature index](#find-a-feature)

## USB and desktop

The [desktop control panel](../../tools/camera_mcp/docs/USAGE.md#local-qt-console)
combines camera setup, preview, shooting and playback. It can display
Canon’s own screen or a list of ML settings. Use **View only** to inspect
the camera and **Control** to change settings or take pictures.

- **Set up camera** prepares compatible USB RAW modes. **Restore camera**
  or Disconnect puts the previous setup back.
- **Photo** lets you shoot, transfer pictures and merge Night Sight series.
  **Video** lets you pick the type, resolution, rate and codec.
- **Monitoring** includes a live preview, RAW histogram, clipped areas,
  audio levels, battery, free disk time and memory information.
- **PC sound** lets you choose a microphone, check its meter and listen
  through headphones. For supported takes the panel aligns the recording
  with frame times and can use camera audio as a reference. The built-in
  player supports seeking, sound and volume control.

### Record to a computer

| What you want | Which mode to use |
| --- | --- |
| A Canon movie on the PC | Set **Destination → USB** in Movie rec quality. The desktop receiver accepts ALL-I, IPB and MJPEG. A slow or missing receiver can leave all or part of the clip on the card. |
| Lossless RAW without a card file | USB only records 2232 × 1261 at 25p, 14-bit LJ92 with 48 kHz mono sound. |
| Lossless RAW on card and PC | Mirror the 1080p25 LJ92 take with optional sound. Keep both copies until you verify them. |
| An uncompressed RAW stream | Direct USB sends silent 1824 × 774 frames in 16-bit words at a target of 25 fps. |
| A movie made from a USB RAW feed | The optional all-sizes recorder makes an MP4 with PC microphone sound. It needs a separate recording script and a compatible USB size. |
| Experimental 4K over USB | Separate tools capture [idle 4K25 or RAW12 alongside a Canon recording](../../tools/5D4_TOOLS.md#experimental-4k-and-wide-captures). The idle tool can compress on the PC. |

The all-sizes option requires an external `record_raw.py` and a workspace
with camera locking. The [panel integration](../../tools/camera_mcp/gui/full_raw.py)
checks `FULL_RAW_SCRIPT` and `FULL_RAW_ROOT` before it starts.

### Connect and transfer files

The [USB mode selector](../../modules/usbplus/README.rst) can remember
your choice. **PTP** is the usual camera connection. **Files** starts
read-only. **Webcam** sends a Live View preview. Webcam and RAW streaming
use Linux companion tools.

**File storage** exposes the actual SD disk. **Camera FS** presents the
card as a mounted folder with Live View off, or provides a read-only card
view and sensor disk in stock 1080p25 Live View. Back up the card before
using writable storage and eject it on the computer before disconnecting.

### Work with saved files

- **Clips.** [Inspect, verify, copy or recover MLV files](../../tools/5D4_TOOLS.md#choosing-a-capture-or-recovery-tool),
  [repack a recording](../../tools/5D4_TOOLS.md#repack-an-entire-recording)
  or [compare mirrored takes](../../tools/5D4_TOOLS.md#paired-clip-verification-and-writer-budget).
- **Photos.** [Grab a silent Live View DNG](../../tools/5D4_TOOLS.md#silent-live-view-frames)
  immediately or on motion or focus return. Other tools support
  [Dual Pixel RAW highlight blending](../../tools/5D4_TOOLS.md#dual-pixel-raw-highlight-blending)
  and [timelapse deflicker and row checks](../../tools/5D4_TOOLS.md#timelapse-deflicker-and-row-gain-checks).
- **Timing.** Export the [lens timeline](../../tools/5D4_TOOLS.md#raw-lens-timeline)
  or [synchronize an external motion sensor](../../tools/5D4_TOOLS.md#external-imu-synchronization)
  with the recording.

[All desktop tools](../../tools/5D4_TOOLS.md) · [Back to feature index](#find-a-feature)

## MCP camera control

**mcpusb** lets software control the camera over USB using the Model
Context Protocol (MCP). The [Python bridge](../../tools/camera_mcp/docs/INSTALL.md)
supports standard input and output or a TCP listener. The desktop panel
also supports RawUSB. Only one program can control the USB connection at a time.

**MCP USB writes** defaults to OFF. The selected access profile persists
across restarts. **MCP confirm each** and **MCP confirm next** control
local approval for protected actions. Check the [permission guide](../../tools/camera_mcp/docs/SECURITY.md#controls)
before changing access.

| Task | MCP features |
| --- | --- |
| Operate the camera | Inspect Canon and ML settings, change supported values, view the camera screen, send keys or tap coordinates. |
| Shoot and focus | Request photos, bursts, focus stacks, autofocus, lens steps or AF calibration. Check which lens steps the camera confirmed. |
| Record and preview | Query formats, control recording, pull Live View previews and request RAW snapshots. Continuous media uses separate USB services. |
| Run module actions | Make or stop a creative picture, save an armed pre-capture, start or cancel an HDR+ merge, or request a high-speed RAW clip. |
| Manage files and software | Browse cards, transfer files, manage modules, stage signed updates and check their status. |
| Monitor a session | Inspect camera state, jobs, events, sensor readings, diagnostics, memory, power and display settings. |

The [complete MCP tool map](../../tools/camera_mcp/docs/FEATURES.md)
distinguishes camera operations, host-only tools and unavailable requests.
See [hardware test coverage](../../tools/camera_mcp/docs/HARDWARE.md)
for limitations on the 5D4.

[Back to feature index](#find-a-feature)

## Menus and maintenance

Use the classic ML interface or browse ML pages inside Canon’s menu.
**My Menu** collects favorites. Hide unused entries with **Customize Menus**. **Recent** and **Changed** help you find
settings again. Config options cover saving, presets and restoring defaults.

- **Files.** File Manager browses, copies and deletes files. Image file
  naming displays the prefix and counters on this port.
- **Formatting.** [Preserve ML and Settings](../../modules/cardfmt/README.rst)
  is available for the SD card that holds ML. **Formatting still erases
  photos, movies and ML/LOGS.** Back up the card first.
- **Automation.** [Lua](../../modules/lua/README.rst) runs camera scripts,
  including movie start and stop. Module settings also control whether
  modules load after an unclean shutdown.
- **Diagnostics.** Check shutter count, lens information, free memory,
  image buffers, tasks and GUI events. Capture screenshots, benchmark
  cards and test RAW storage and memory latency. The 5D4 EDMAC viewer
  shows cached register information. The console displays messages from
  ML and scripts.

### Which module do I need?

The standard package contains the following modules. Inclusion in the ZIP
does not automatically enable a module. Check **Modules** if a feature is missing.

| Feature | Module names |
| --- | --- |
| RAW video, playback and two-card recording | `mlv_lite` |
| Canon movie length, sharpening and high-speed RAW | `long_mov`, `mv_sharp`, `hfr_clip` |
| Night Sight, creative pictures and lightning | `silent`, `longexp`, `storm` |
| Film simulation and Darkroom | `filmlook` |
| Focus, framing, exposure and sequence guides | `mfconf` |
| Auto Exposure, AF calibration and timelapse | `autoexpo`, `dot_tune`, `adv_int`, `deflick` |
| USB media and computer control | `rawusb`, `mcpusb` |
| Card formatting, file management and image names | `cardfmt`, `file_man`, `img_name` |
| Benchmarks and diagnostics | `bench`, `rawbench`, `edmac` |
| Scripting and the included game | `lua`, `arkanoid` |

[5D4-specific package list](modules.5d4) · [Shared package list](modules.included) · [Back to feature index](#find-a-feature)

## Build-dependent formats

The following options explain differences between builds. For normal
recording, use the [RAW table](#raw-video-sizes-and-frame-rates) or
[Canon movie table](#canon-movies) above.

- **H.264 crops.** The experimental options are 1920 × 960, 1920 × 800, 1440 × 1080, 1088 × 1080, 1600 × 900
  and 1280 × 720. The [encoder](../../src/h264_depth_5d4.h)
  is copied from the camera into RAM on demand. This path needs camera testing. The movie menu keeps H.264 at 8-bit.
- **Wider RAW and open gate.** The [format picker](../../src/menu_sizes_5d4.h)
  recognizes additional sizes only when a matching recorder offers them.
  The standard recorder does not expose those entries.
  The picker also knows about these potential frame sizes, listed here
  so you can identify a build that uses a different recorder.

  | Recorder family | Size entries in the picker only |
  | --- | --- |
  | Every pixel | 6656 × 2000, 6144 × 2128, 5760 × 2128, 5120 × 2128, 4608 × 2128, 4096 × 2128, 3840 × 2128, 3072 × 2128, 2560 × 1440, 1920 × 1088 |
  | Merged rows | 6656 × 2000, 6656 × 1872, 5120 × 2128, 4096 × 2128, 3840 × 2128 |
  | Full width | 2240 × 4464, 2240 × 3780, 2240 × 2812 |
  | USB only | 6656 × 4472, 6656 × 2232 with or without row merging |

  The 2560 × 1440 entry here refers to a different readout from the
  standard 4K25 RAW12 crop of the same size.

- **Research results.** The experimental dual-encoder 4K25 RAW14 path is
  separate from the RAW12 menu. The [5208 × 2214 experiment](../../doc/research/5d4-wider-4k.md)
  produced a frame in memory. It did not establish continuous recording
  to a card.

[Setup and usage](README.md) · [Research papers](../../doc/research/README.md) · [Back to feature index](#find-a-feature)
