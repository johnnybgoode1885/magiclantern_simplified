# 5D4 1.3.3 RAW benchmarks

## Quick start

Run these commands at the ML repository root. The host tests require Python 3
and a native C compiler. Every 5D4 package build runs the recording and
benchmark checks and writes `platform/5D4.133/build/rawbench.json`.

```sh
python3 -B platform/5D4.133/check_recording.py
python3 -B platform/5D4.133/check_rawbench.py /tmp/host.json
python3 -B tools/rawbench.py simulate --mib 128 --mbps 80
python3 -B tools/rawbench.py simulate --mlv take.MLV --mib 128 --mbps 85 --pause 5:500 --pause 30:1000
python3 -B tools/rawbench.py report RAW4K.LOG > take.json
python3 -B tools/rawbench.py report RAWBENCH.LOG > sweep.json
python3 -B tools/rawbench.py compare reference.json take.json --tolerance 10 --fail
```

## Matched takes

Use 1080p25, 14-bit Canon, Verify on and Sound off for the first pair.
Keep the scene, exposure, raster, card, clock settings and recording duration
fixed. Log the build identifier, card free space, Live View history and USB state
separately. Record cold starts separately from subsequent takes. Change just
one setting per pair. Alternate order and repeat each pair at least three
times before drawing conclusions.

Enable **RAW video → Profile LJ92** for short manual takes. Allow log export
to finish before powering off. Repeat with profiling off to check the effect
on aggregate saved frames, overruns and encoder time. Compare **Card warm-up → Before LJ92 take** Off
and Prewrite with **At startup** off, then Sound and Verify separately. Compare USB disconnected with
connected using manual recording on both sides. Compare Huffman tables offline at the same precision. Validate clips independently with a decoder.

With the combined bridge in PTP mode, the 5D4 selected for movie Live View,
Canon 14-bit selected, RAW enabled and menus closed, this command records
three real 13-second takes. It uses the camera's existing recording guards
and timed stop. It does not change settings. Choose a fresh output directory.

```sh
python3 -B tools/rawbench.py record runs --takes 3
```

Timed test takes always enable profiling. The tool checks recorder readiness,
samples the camera uptime around the start command, then waits for idle
before downloading any log. It checks the USB length and CRC, verifies the
most recent camera request timestamp and saves that session with a JSON
report. Later takes must also append to the previously fetched log. The bridge
can only fetch RAW4K.LOG up to 512 KiB. Archive large logs beforehand.
The first take cannot check remaining log capacity without a card read.
If the bridge refuses an oversized log, retrieve it with a card reader.
A controller error can leave a timed take in progress. Check camera state
before retrying. Clips remain on the card. Keep logs and clips private.

## Reading the measurements

A profiled take allocates about 47 KiB for trace arrays and output buffering
at recorder entry and releases it on exit, including early cancellation.
A failed allocation aborts that profiled take. Ordinary manual recording
with profiling off reserves no trace arrays.
Three single-producer arrays retain the first 384 captures, successful
encodes and video write attempts independently. Excess counts appear in
`dropped_samples`. These are omitted trace rows, separate from frame loss.
Use the whole-session counters for overruns, retries and capture errors.
A full trace generally covers a 13-second take at 25 fps. Logs use the
32-bit microsecond clock modulo 2^32. Use short takes.

- RPMETA identifies request uptime, format, dimensions, crop origin, card,
  verification, prewrite, audio, meter mode, ring size and output areas.
  Legacy traces remain readable. Strict comparisons require new metadata.
- RP1 stores row counts and elapsed microseconds since acceptance of the
  record request. Dispatch includes any wait before recorder entry. The
  open/header interval includes file creation. SRM includes the space query.
  Prime includes PCM subscription and ring setup. Audio reports the remaining settle time. Tasks follows any
  warm-up. Notice times the OSD request. Close includes finalization.
  These are software milestones. They cannot measure physical switch or
  LCD presentation latency.
- RPC measures capture kick and post-kick checks. First capture is the start
  of the first successful kick. Intervals use successful captures only. RPE includes allocator
  time and all attempts through successful encoding. Engine, readiness,
  callback and stop describe the final attempt. Intervals overlap.
- RPW measures synchronous video FIO calls. Depth is sampled at completion,
  before retiring the batch. The first saved timestamp is the first
  successful call's return, without a durability guarantee. Audio, padding,
  headers and file rollover are excluded from video throughput.
- RPCAL estimates the cost of collecting three rows and five extra timer
  reads per frame over 256 iterations after recording. Use an on/off pair
  to measure end-to-end impact. RPEND terminates a complete trace.
- Percentiles use nearest rank. Times are elapsed wall time. An over-budget
  sample exceeds the nominal frame period. A batched write or small timing
  jitter can exceed this period without losing a frame. Legacy log counters
  remain readable, without deriving percentiles from selected slow writes.
- Compare checks the latest session and requires complete, untruncated
  profiles with matching recorded settings and frame budgets. When present,
  USB status must also agree on format, verification, audio and timing.
  Match exposure, physical card, scene and duration separately. Use separate
  reports to evaluate deliberate setting changes. With `--fail`, any
  candidate losses, failed writes, capture failures or empty take fail
  independently of the tolerance for startup and latency P99 increases.
  The campaign also stops after a recording failure and keeps the report.

## Standalone camera tests

Enable the separately packaged **rawbench** module and restart. It is off
by default. With Live View off and the camera idle select **Debug → RAW
benchmarks**. Leave Live View off throughout. MENU cancels between transfers.

- **RAM copy sweep** uses allocated uncached buffers up to 4 MiB per side.
  It verifies each copy outside the timed interval.
- **Write sweep** uses the selected CF or SD card. Allow 512 MiB free.
  It refuses an existing RB54.TMP, requests exclusive creation and writes
  up to 245 MiB before closing and removing its own temporary file.
  An interruption can leave the file behind. Inspect it before retrying.
  Series use 4 KiB through 32 MiB where allocation succeeds, increasing
  then decreasing, with 4 KiB aligned and 512-byte-offset source buffers.
  The sweep uses synchronous open flags. Recorder conditions differ.
- For tail latency choose **Latency size**, then **Write latency**. This
  separate test writes 200 blocks of that single size, alternating alignment
  for 100 samples each. Four sequential temporary files of 50 blocks keep
  the peak file size at 1600 MiB or below. Allow 267 MiB free beyond one
  temporary file. At 32 MiB the test writes **6.25 GiB in total**. Open and
  close times are summed across files. No smaller size is substituted.
  Inspect sample counts and completion status before reading P99. Repeat
  the test to check variability between runs.
- All tests append to ML/LOGS/RAWBENCH.LOG on the ML card. RB1 records maximum
  buffer size, timer overhead and open/close durations. RBS rows contain
  size, source offset, elapsed microseconds and success. Quick sweeps
  provide two samples per size and alignment for throughput screening only.

## Scope of host results

The synthetic benchmark runs the production allocator against a reference
scan, including wraparound, and validates the recorder and card sweep with
mock timers and storage. Its timing includes the reference and process
startup. The synthetic Huffman report gives Canon and alternate bit counts
for two-component predictor-1 differences across eight patterns and three
precisions. Canon 10-bit is unavailable. Marker overhead, byte stuffing
and hardware execution are excluded.

The FIFO model uses a constant frame cadence, decimal MB/s and binary MiB.
It retains a complete VIDF block until its serial service finishes.
Pauses interrupt service at zero-based arrival indices. Completed blocks
are released first. An in-flight block remains pinned and waiting transfers
start later. Simultaneous delays add together. Repeated pauses form
a separate combined scenario. Replay reads block sizes and timestamps from
one MLV segment, including frame padding. Missing frames cannot be reconstructed.
The model excludes audio, encoder contention, DMA ownership, allocation
fragmentation and actual write batching. Use it for sensitivity analysis.

## Isolating capture, encoding and storage

Use the latest full 5D4 runtime for task accounting. A module-only update
works with the previous recovery runtime but cannot add the core task
counter. If there is no CPU sample the report omits the CPU field.

In movie Live View set 1080p25, RAW enabled, Canon 14-bit, Sound and
pre-recording off. Let the geometry stabilize. Keep Verify, metering,
exposure and scene identical. Run these independent RAW menu actions.

1. **Test capture RAM** runs capture and optional verification for ten seconds.
2. **Test LJ92 RAM** also runs the encoder and releases complete JPEGs in RAM.
3. **Profile LJ92** with ordinary REC records a real clip. Stop after ten seconds.

The first two actions intentionally discard all frames, create no MLV and
append diagnostics to RAW4K.LOG after the test. REC cancels them. They
do not change the behavior of subsequent REC presses. The tests require
the same Live View mode and enforce the existing SRM stop condition.
The recorded profile batch selector caps the number of frames per write
only on profiled takes. Default preserves the build's existing limit.
It cannot override grant boundaries or the 16 MiB write cap.

Save one report per condition. A report may contain several sessions.
Comparison uses the latest session. Keep the USB labels accurate. They
are operator declarations for manual recordings, not cable detection.

```sh
python3 -B tools/rawbench.py report capture.LOG --usb disconnected > capture.json
python3 -B tools/rawbench.py report encode.LOG --usb disconnected > encode.json
python3 -B tools/rawbench.py report disk.LOG --usb disconnected > disk.json
python3 -B tools/rawbench.py compare capture.json encode.json --factor mode
python3 -B tools/rawbench.py compare encode.json disk.json --factor mode
python3 -B tools/rawbench.py compare disconnected.json connected.json --factor usb
python3 -B tools/rawbench.py compare default.json capped.json --factor batch
python3 -B tools/rawbench.py integrity take.MLV take.M00 --fps 25 --fail
```

Use `--factor` to allow exactly one named setting to differ. Also supported
are modules, verify, prewrite, meter, remaining, settings_log and sound.
Change one module at a time and restart for module comparisons. For USB
comparisons use manual starts in both conditions. Record the USB state as
connected, disconnected or active. The automated runner always has a
connection. A deliberate factor experiment is exploratory. Validate
regressions separately with otherwise identical settings and `--fail`.

Observed capture and encode fps use successive successful event times.
Saved fps includes first capture through final sampled video write.
These measure service at the configured sensor cadence, bounded by
25 fps in this mode. They do not establish maximum hardware fps.
No sensor or storage clock changes are performed.

### Extended measurements

- RPMOD lists loaded modules and RPOPT records batching, PRE, settings and
  remaining-time display. PRE intentionally discards history and cannot
  be used for strict loss comparisons.
- RPENV includes output area capacity, peak published bytes, accumulated
  frame overhead including header padding, skipped segment suffixes and
  encoder attempt counts. Peak excludes unpublished work and reservations.
- RPH and RPB cover the entire take with per-task histograms. Counts, maxima
  and sums are exact. P50/P95/P99 upper bounds use power-of-two bins. Some
  intervals overlap. A callback interval includes scheduling latency.
  DMA first and active reflect observed cursor movement. A transfer already
  in progress at first observation makes the observed active interval short.
  Overlap categories group captures and encode attempts by video write activity.
  They cannot directly measure DRAM bus utilization or distinguish card
  firmware stalls from filesystem stalls. Headers include any USB mirror work.
- RPCPU uses the existing DryOS dispatch hook and wraps the 20-bit timer.
  It splits elapsed intervals among writer, capture, encoder and all other
  tasks. Interrupts count toward the interrupted task. Other includes idle.
  Inspect coverage_ok before using these shares. Gaps longer than one timer
  wrap can undercount. No dispatch counters are collected outside profiled runs.
- RPT samples cumulative frame counts, queue and raw temperature readings
  about every ten seconds plus a final sample. Plot changes between samples.
  The first 120 samples and final point are retained. Use manual recording
  for thermal runs. No conversion to degrees is assumed.
- The extra timer reads and histogram updates have a cost. RPCAL exercises
  the original three row writes only. Compare profiles on and off to
  assess end-to-end impact. Trace storage is now approximately 47 KiB.

**Debug → RAW benchmarks → C vs ARM copy** runs 100 alternating, verified
64 KiB copies per implementation on allocated uncached memory. Run idle
and again with Live View active, without recording. The timed region
excludes setup and comparison. The ARM kernel is benchmark-only. Host
build checks also exercise both kernels under qemu-arm when available.

**Integrity** scans LJ92 MLV pieces in supplied order. It checks contiguous
frame numbers, increasing timestamps, gaps over 1.5 frame periods, JPEG
boundaries and adjacent identical compressed payloads. Reported positions
are zero-based. Identical payloads alone do not fail the check. Decode and
inspect pixels separately. These checks cannot exclude every torn frame.

## 5D4 RAW standby

For lossless 1080p25, **RAW standby** is on by default for each boot.
The recorder checks the preview buffer swaps and RAW configuration while
idle. It holds no capture buffers between takes. Only a requested take
can initiate a RAW transfer. Turn the option off to compare cold startup.

Use the same crop, table, audio, card and write settings. Start with
audio and prewrite off. Compare two prepared takes with a cold take on
either side. Keep Live View moving between takes. Verify controls are
restored, decode every saved frame, and check for timing gaps and lost
frames before repeating with audio.

Read the final session of RAW4K.LOG or the JSON session's `startup` object.

* `standby` is the setting. `edges` counts recent preview swaps up to two.
  `edge_age_ms` gives the age of the last observation. A fresh preview
  alone cannot prove that a complete RAW frame is available.
* `warm_tries` counts transfer attempts on a prepared preview. `reused=1`
  confirms success. `cold_attempts` counts attempts after fallback.
* `ring_first=1` means a complete, freshly captured slot zero became
  the first frame. `scratch_count` counts extra alignment attempts.
  Audio, PRE, profiling, advice, RAM tests and prewrite exclude this
  shortcut. Use a normal silent clip with verification for this comparison.
* Compare `prime_us`, `ring_us`, `setup_ms` and `first_queue_ms`. With
  verification on, take the unsigned microsecond difference between
  LJEXP 0 and LJEXP -1. It measures session entry to the first capture
  marker, excluding the physical button and dispatch. Check for a
  failed first capture separately. Always compare the first two video
  timestamps as well as total frames and overruns.

## Extra RAW buffer

For 5D4 ML-only 1080p LJ92 disk takes, **Extra RAW buffer** defaults to
384 MiB (raw.5d4.shoot_mode = 4). Select Off, 64, 128, 256, 384 MiB or **Max (test)**. After four
first-job grants the recorder requests one fixed-size suite from the
general shooting pool. The numeric choices round down in 32 MiB steps
and leave a 64 MiB reserve. The loan holds only compressed frames.
With at least 192 MiB of usable loan space, the recorder reserves three
additional RAW inputs in each of the three secondary SRM grants. This
gives the encoder 15 slots to recover from retries. Smaller loans and
rejected requests retain six slots. The first grant still holds the
primed ring, scratch and audio. RAM-only and Canon paths are unchanged.

Trace replay uses the recorded ring length and output segments. For
synthetic pipeline tests with 15 inputs, pass `--expanded-ring` and
`--segments` with usable output sizes after subtracting RAW inputs.
A sustained throughput deficit can still exhaust both queues.

Max is experimental. At 320 MiB or more available it requests whole MiB
up to 512 MiB, budgeting 16 KiB per possible chunk for overhead and
leaving at least 4 MiB according to the subsequent allocator reading.
Below 320 MiB it uses the 256 MiB policy. The 4 MiB floor follows the
backup size in exmem. It does not guarantee enough space for concurrent
camera tasks. Start comparisons with Off and 64 MiB. Each request uses a
fresh suite, with no probe loop. The recorder rejects unusable layouts
or a low post-allocation balance and keeps the original output areas.

The recorder submits one asynchronous request after the four grants.
It checks for a reply once after priming the ring, before frame capture.
Audio uses its own reserved SRM region and can start during the request. A late grant goes straight back to Canon. The recorder skips
new requests until the outstanding callback and any return complete.
A missing callback disables extra buffering until restart. There is no
standby reservation.

Read RAW4K.LOG or the session's `allocation` object in the benchmark JSON.

* `shoot_result=used` means the queue gained extra space. `skip` means
  disabled or ineligible, `busy` means a prior request is outstanding,
  `reserve` indicates insufficient headroom and `layout` an unusable suite.
  `late` means the deadline passed, `denied` an empty reply and `cancel`
  a stop request.
* `srm_us` times the baseline grants. `shoot_submit_us` times submission.
  `shoot_grant_us` measures time to an on-time reply and overlaps setup.
  It stays zero for a missed deadline. `shoot_us` measures submission
  plus collection and validation, excluding the intervening prime. Older
  builds included the blocking wait. Do not add grant time to setup.
* `shoot_before`, `shoot_request`, `shoot_after`, `shoot_usable` and
  `shoot_restored` are bytes. Zero request means no submission. Zero
  usable means no extra area. Only normal release of an accepted suite
  samples restoration. Other clients may affect the reading. If the
  encoder cannot stop, the recorder retains its buffers until reboot.

Each blocked frame counts once at its first wait, either a full 512-entry
queue (`queue_full_waits`) or lack of a safe DMA window (`placement_waits`).
Check actual overruns separately. More RAM absorbs temporary stalls and
cannot sustain an input rate above card throughput indefinitely.

For profiles using extra RAM, `RPAREAS` records the first-job grant
count followed by all usable area sizes in bytes, in queue order. Trace
replay validates these sizes against the profile and preserves boundaries.

## Host pipeline replay

Run from the ML checkout with a host C compiler. Omit --mlv for synthetic
frames. The default models four aligned SRM grants using the current recorder
constants. The first grant holds parameters, thumbnail, input ring and
scratch space. Use `--grants 1` through `--grants 4` for fewer or more grants,
`--unaligned` for inward rounding of each base and end, and `--reserve-audio`
to reserve the PCM ring as on an audio-enabled take or older silent builds.
Audio writes themselves are excluded. To override the layout entirely,
supply usable output sizes in MiB with `--segments`.

```sh
python3 -B tools/rawbench.py pipeline --mlv clip.MLV --mbps 85 \
  --segments 16 48 48 48 --encoder-us 30000 40000 45000 --call-us 500
python3 -B tools/rawbench.py pipeline --pause 30:500 --pause 32:100 --spike-us 80:60000
```

Each run sweeps fixed caps and the recorder's adaptive batch selector at
one bit depth. Adaptive replay takes the longest contiguous prefix of up
to 12 ready records in one memory grant. Its byte cap is 8 MiB below five
queued frames, 12 MiB at five through nine and 16 MiB at ten or more.
Fixed caps keep their 16 MiB ceiling. The host compiles the production placement, span and batch
helpers. It simulates a finite capture ring, one serial encoder and one
serial writer. The input slot stays occupied until encoding completes.
The output reservation uses the recorder maximum. Publication consumes
only aligned JPEG and header space. Writes release a whole batch on completion.
Simultaneous completions precede arrivals. RAW camera profiling uses fixed
caps unless Ring pressure is explicitly enabled. Use trace replay for that mode.

The host-only recovery row limits a write to two frames when at least
two input slots are occupied (including any capture in progress). Otherwise
it uses the normal frame cap. Compare write_calls and dropped frames across
several --call-us values before considering a change on the camera.

Both injections use zero-based arrival numbers. A pause adds milliseconds
of unavailable storage service, including to an in-flight transfer. A spike
adds microseconds of encoder work to that input if admitted. Each is repeatable
and additions accumulate. Subtract normal transfer time before interpreting
a measured write as extra delay. Timing defaults are synthetic. Confirm the pool against RPENV.
Input sizes exclude VIDF header and prefix space and retain trailing padding.
Missing captures cannot be recovered. Arrival times use the requested FPS,
without source timestamp gaps, audio, chunk changes, or scheduler effects.

Compare dropped frames, first_drop, peak_ring, peak_queue, blocked_us
(time with input waiting exclusively for output space), write_calls and
finish_us (elapsed through final drain). Queue depth includes active writes.
A higher peak with zero drops can still indicate a shrinking safety margin.
The platform build checks deadline ties, encoder spikes, mid-write stalls,
lease changes, batch caps and ring exhaustion using synthetic inputs.

## Reconstructing storage service

```sh
python3 -B tools/rawbench.py service clip.MLV RAW4K.LOG
python3 -B tools/rawbench.py pipeline --mlv clip.MLV --service-log RAW4K.LOG \
  --mbps 80 --capture-us 30000
```

Use one unsplit video-only take with a matching filename and a complete
write history. A download prefix ending in an underscore is accepted.
The service command joins rounded first/slow offset and length records
with the exact trailing LJBATCH rows. It excludes warm-up and rejects
missing, ambiguous or overlapping coverage. The early timer includes
header work and rounds down to milliseconds. Trailing FIO times have
microsecond resolution. Active rates omit time between calls. Compare
missing_periods inferred from timestamps to overruns separately.

For replay, choose a service rate appropriate for ordinary writes
(under_250ms_MBps is an estimate). Each call lasting at least 250 ms adds
only its excess duration over modeled transfer and call costs, once, to the
batch containing its first output ordinal. This assumes the stall follows
output progress across changes to batching. Unreached ordinals never add
delay. Do not combine --service-log with --pause. The optional --capture-us
reserves input at arrival but delays encoder access until capture completes.
It defaults to zero and cannot exceed one frame period. Capture duration,
usable segments, and encoder cost remain scenario inputs.

Two scheduler heartbeat tasks now run only during profiled saved takes.
The slow write log says disabled for ordinary recordings. A gap of -1 means
the heartbeat was no longer running. RAM tests omit these tasks as well.

## Repeated takes and output pressure

For saved LJ92 takes, record with Sound on, then off, then on again.
Check audio callback counts, settle_ms and RPENV pool size for each take
with the same grants. A silent take skips the audio wait even when the
ADC stream is still running. With sufficient space it returns 768 KiB to
the JPEG pool. A canceled audio wait checks for stop every 20 ms.

The encoder retries a failed reservation after the writer advances the
queue tail. It checks for a missed signal every 20 ms with a semaphore,
or every 5 ms without one. The no_space counter counts wait iterations,
which makes it sensitive to timeout settings. Use alloc_wait_ms and the
space_wait histogram for comparisons across builds.

## Video write gaps and recovery

In logs marked `gap_version=2`, `idle_with_queue_ms` counts time between
video FIO calls when at least one JPEG was already published. It includes
time spent on other work such as audio, headers, rollover or display.
Earlier builds could count empty-queue waits and miss gaps within a drain.
Compare only matching versions. The first call has no preceding gap.
Profile histograms split each interval into `writer_empty_gap` before the
next batch's first frame was published and `writer_backlog_gap` after
publication. Their sums include all calls, even beyond the RPW row limit.

The host report's `write_window` covers the sampled successful RPW sequence
from first entry to last return. Any failed call invalidates the window.
For archived video-only takes, `service` reports `exact_tail` for consecutive
trailing LJBATCH rows with microsecond timestamps. Earlier rounded rows are
excluded from that window. Both reports compare the bytes in the window
against the time budget for exactly those frames. Active MB/s omits gaps.
Elapsed MB/s includes gaps. The nominal surplus is frames served minus
elapsed time in target frame periods. A positive result measures potential
queue recovery during that interval. It cannot establish actual queue depth.

`RPW.per_frame` divides each call's duration by the number of frames written.
Each batch contributes one sample. The raw call duration remains important
because all its frames occupy memory until return. Comparison checks peak
write time, allocation time and capture interval alongside p99 to catch a
single stall. Regenerate both input reports with the same host tool.

## Capture cadence, sound and exposure

The profile reports missing periods between successful capture timestamps.
An overrun can skip a period before the camera assigns an ID. Compare these
estimates with recorder counters and the saved VIDFs separately. Never sum
overlapping indicators. For disk takes with Sound enabled, the campaign
also checks for missing AUDF blocks, drops and audio errors. The standby
section brackets each take with cached camera readings. Verify adds a
bounded property change log with frame numbers, microsecond ticks and raw
ISO, Auto ISO, shutter and aperture codes. Frames -1 and -2 mark session
entry and the end of the drain. The cache may lag the sensor. A dropped
event count means the middle of the trace is incomplete.

Direct start waits for timestamped PCM from a completed callback or the
existing callback limit. Prewrite retains the two-callback lead. Validate
cold and reused streams separately, including a short stop and an external
synchronization reference. Compare the audio settle time, first capture,
first saved frame and worst write.

Writer schedule lag accumulates the batch time and preceding gap minus
the nominal frame budget for the batch, with a floor of zero. Idle gaps
may include time waiting for a producer. Treat this as a timing measure,
independent of physical buffer occupancy. The recorder's adaptive budget
charges inter-write delay only when the next batch already had queued data.

Use `tools/5d4_stream_ingest.py TAKE.MLV --output NEW_DIR` for verified
local copies. The frame timeline maps packed output indices to original
timestamps and split offsets. The report compares PCM duration with the
last video timestamp plus one nominal period. No samples are trimmed or
frames synthesized. A positive difference means audio extends past this
estimated end. Physical sync requires a common reference event.

## Replaying a recorded pipeline offline

Use one finalized 25p LJ92 piece and its matching, complete RP1 disk profile.
PRE, split clips, truncated profiles, failed writes and unbounded encoder
failures are unsupported. Preserve both files. These commands read local files.

```sh
python3 -B tools/rawbench_trace.py take.MLV RAW4K.LOG --second-mbps 45 > reference.json
python3 -B tools/rawbench_trace.py take.MLV RAW4K.LOG --second-mbps 45 --against reference.json
python3 -B tools/rawbench_trace.py take.MLV RAW4K.LOG --second-mbps 45 --stripe-test
python3 -B tools/rawbench_huffman.py take.MLV --bits 14
python3 -B tools/rawbench_huffman.py take.MLV --bits 12
```

`measured` joins capture IDs, VIDF times, padded JPEG lengths, batch boundaries
and write completions. It independently totals published bytes and records
still owned by the writer. Use the separate ingest verifier for payload integrity.
`simulated` starts at first capture. The baseline uses recorded batch limits
and pressure policy. Examine its saved count error, queue peak, calls and
drain time before interpreting any alternate schedule.

* A missing 40 ms slot inherits the preceding successful frame's cost and
  size. Failed jobs divide the bounded interval between successful encodes.
  A dropped slot never reaches the encoder. There is one encoder and each
  in-flight input stays owned until completion. Each grant must fit the
  worst-case JPEG before launch. Placement options compare FIFO, resetting
  an empty pool and using narrow or wide free extents.
* Window and prefetch sweeps assume a periodic phase reference, since RP1
  lacks exact engine phase events. Only the prefetch experiment overlaps
  preparation. Neither changes live launch guards. A pressure warning uses
  up to 16 completed batches to estimate less than a second of headroom.
  It cannot foresee a new stall or account for all fragmented space.
* The primary service curve charges recorded gaps and large stalls once at
  the corresponding byte offsets. Beyond observed bytes it extrapolates
  median service cost. The extra-ms rows add 1 ms per call. The prepay row
  moves up to 10 s of excess over median service from one slow write to
  startup and includes it in finish time. This optimistic estimate makes
  no assumption about the cause of the stall.
* The second lane assumes independent service in decimal MB/s. Only a
  contiguous prefix of completed records is released. The `dual_limited`
  row caps secondary batches to one input ring's duration at the assumed
  rate, allowing a minimum of one frame. The fault rows model
  short writes, disconnects and one-second timeouts, retaining unresolved
  batches. The optional stripe test runs two host workers on temporary
  fragments with and without POSIX preallocation. It needs free temporary
  storage for one clip and enough modeled service to retain every recorded
  frame. It checks ordered CRCs and the entire reassembled SHA-256 including
  audio and metadata. Host file times cannot establish simultaneous SD/CF speed.
* The comparison requires matching input counters, frame metadata, settings
  and second-card assumption. It exits 1 for a missing scenario, extra
  losses or failures, incomplete runs, unsafe fault handling, more than
  5% extra finish time or over one extra frame period of allocation blocking.
  Invalid input exits 2. Package checks use synthetic minimum saved counts,
  corrupt data, grant boundaries, phase guards and fault injection.

### Experimental recorder controls

**Adaptive writes → Ring pressure** limits the queue-depth byte budget further
by capping frame count to available input slots, with a minimum of one
when data is ready. This also applies to profiled disk recordings.
**Huffman advice** samples 2,048 predictor differences from a completed
RAW14 prime once per Canon 14- or 12-bit disk take. It logs an alternate
format only if the estimated savings exceed 3%. It leaves the configured
recording table unchanged. A failed prime skips sampling. Both experiments
default off. Custom table access remains unverified on the camera.
Use `rawbench.py compare` with `--factor pressure` or `--factor table_advice`
and change one setting at a time. RPPOLICY logs those two flags and RPMETA
reports the actual format. Older traces default to both flags off.

The training tool uses a native little-endian C compiler and the recorder
decoder and sampler on a RAW14 clip or a recorded Canon12 clip. It trains on the first
half and uses the final training frame as a proxy for the prime. The second
half supplies the validation costs and sample votes. For RAW14 input, the 12-bit estimate
uses `(source + 2) >> 2` with the 14-bit scan midpoint. Saturation behavior
at the white limit needs separate validation. For Canon12 input choose
`--bits 12` to measure the decoded samples without reducing them again.
`sample_disagreements` compares advice with the cheapest table, while
`margin_disagreements` applies the same 3% margin to both decisions.
Rates cover predictor codes and magnitude bits only. They omit stuffing,
headers, padding, PCM and hardware latency. Generated code lengths remain
host-only. Check other scenes before considering any new table.

### Diagnosing stalled video writes

`rawbench.py report` lists calls lasting at least 250 ms under
`profiles[].writer_stalls.calls`. The interval covers the synchronous
FIO write after header preparation. Capture starts and encoder completions
are counts from the recorded trace, so check dropped_samples first.
Queue depth is sampled at return, before the writer releases that batch.

During profiled disk runs only, the existing lower-priority heartbeat
samples the writer through DryOS task information after 250 ms. A successful
sample is followed by at least 100 ms before another sample on the same call.
Samples are buffered in RAM and logged after capture. RPWAIT holds count,
query errors and a capacity flag. RPWS holds the zero-based RPW index, age
in microseconds, task state, wait code and wait value. Use wait fields only
when state bit zero is set. Raw codes and values are for correlation, with
no pointer dereferences. A waiting task alone cannot distinguish card latency
from a filesystem lock. Sampling can miss short waits or fail to run while
the CPU is busy. Absence of samples is inconclusive. Profiles without these
records remain readable. Recheck aggregate results with profiling disabled.

### Encoder failures during the final frames

After capture exits, the encoder is the only task polling the Live View
preview address. While it waits for a completion it can miss a swap.
The first changed address on resuming is therefore only a baseline.
During drain, Start requires a later change whose entire possible age
fits the existing 2–10 ms window. The recorder checks the upper limit
again before Start. A stalled preview can cost up to the existing 300 ms
phase timeout per attempt. There is no blind launch on a drain timeout.
The active capture policy, completion timeout and retry count are unchanged.

With profiling enabled, run `python3 -B tools/rawbench.py report RAW4K.LOG`
and inspect `profiles[].encoder_failures`. This works with Verify off.

* `unpublished` lists good capture IDs without a published encode when
  both series are complete in record or encode mode. It is null otherwise.
  A missing ID alone does not establish the reason.
* `attempts` is null on legacy profiles. New profiles log RPFAILS with the
  total and RPFAIL for the first 32 failed encoder calls, buffered in RAM
  until the profile dump. `truncated` counts omitted attempts.
  `recovered` indicates a later publication of that frame if known.
* Each RPFAIL gives frame ID, one-based attempt, start relative to the
  profile origin, duration, reason code, drain flag, observed phase at
  gate acceptance, age of last capture kick near launch, completion wait,
  completion wakes and engine error. Times are microseconds. Unknown
  phase and kick age are UINT32_MAX on disk and null in the report.
  A wake may belong to an earlier attempt. The reason records the last
  rejection observed by the encoder, not a diagnosis of the hardware.
  Verify's separate source-change check still uses its own trace.

The host checks exercise delayed observations, preemption, frozen previews,
clock wrap, expired launches and capped failure logs. The gate fixture also
runs as ARM code when the cross compiler and qemu-arm are available.

## Direct startup and placement telemetry

Before LJ92 take defaults to Prewrite (raw.5d4.prewrite2 = 1).
Select Off for a direct start. At startup is a separate option.
Prewrite spends up to 64 MiB on padding and may delay capture by seconds.
It can move a slow card write into setup. The extra RAM absorbs later
stalls only until the queue fills. Both controls save independently.

Compare matched idle intervals, scenes and audio settings. Track setup_ms,
pad_sample, write_max_us, max_q and overruns. The live rate averages
non-audio bytes over accumulated write time, so it may climb gradually
after one long write. Check individual writes before inferring a change
in bus speed. A continuous file can end early when the queue fills.
Check the expected duration and count alongside frame gaps, decoded
frames, audio drops and the PCM endpoint.

The preview selector can already match. Check selector_ready, reused,
cold_attempts and prime_us to distinguish retained geometry from a
successful warm kick. pcm_lead_us measures how long audio had to deliver
samples during ring setup. Do not add this interval to setup time.

The fixed input pitch and height determine the capture slot stride with
a 64 KiB minimum guard rounded up to a page. Output DMA keeps its full
5 MiB contiguous requirement. Replay accepts legacy 5 MiB input slots
as well. segment_moves counts placement transitions and max_tail_bytes
reports the largest remaining suffix at a transition. Cumulative skips
include multiple laps. Profiled prewrites log pad_sample rows separately
from video RPWS indices. Their wait values identify a sampled task state
and cannot identify physical card activity on their own.
