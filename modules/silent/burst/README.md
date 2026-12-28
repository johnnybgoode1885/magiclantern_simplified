# HDR+ and Night Sight

**Shoot > HDR+ / Night Sight** takes a series of RAW exposures that can be
combined into one DNG to reduce noise. It can also merge existing CR2 photos.
Night Sight is experimental. It has been tested on one EOS 5D Mark IV with
firmware 1.3.3. **Put the camera on a tripod or another firm support.**
Keep it still until the series ends. This is not for handheld use.

## Shoot Night Sight

Choose **Shots** from 2 to 100. **Shutter** defaults to **Electronic** unless
you have saved a different choice. Set up the camera as described below,
highlight **Shoot Night Sight** and press **Q** once. SET shows help.
Keep the camera on and leave the cards in place until it finishes.

### Electronic

1. Select movie mode, 4K 25p and Live View at normal magnification. Stop any
   recording and turn off RAW overlays.
2. Use fixed ISO and set the shutter time by hand to 1/25 s or faster.
   Set photo quality to RAW. Turn Movie Servo AF off and switch the lens to
   MF or focus before starting.
3. Press **Q** on **Shoot Night Sight**. The screen goes black as Live View
   switches to whole-sensor readout. The counter shows saved shots. There
   is no shutter click per frame and no fallback to Mechanical.
4. To finish early, hold the shutter halfway or press the record button.
   The camera keeps the frames already saved. Wait for Live View to return.

On the camera tested, the first shot took about 5 seconds from pressing Q.
Eight shots took about 13 seconds in total with a fast CF card and about
20 seconds or more with a slower SD card. The sensor can supply about
11.9 frames per second. When memory is full the camera skips incoming
frames until it has room again. The interval between saved shots can vary.

Allow **55 MB per shot** plus 64 MiB of free space. The camera tries the
photo card first. If the initial write check fails, it can use the other
card and tells you on screen. Look in the photo folder for
`NSGT####.MLV`, an uncompressed RAW series. After 78 shots the rest go into
`NSGT####.M00`. Keep both parts together. Electronic always merges on the PC.

`ML/LOGS/NIGHT.LOG` records card errors and series totals. Its `frames_ms`
field gives write times for up to the first 24 saved frames. If the camera
asks for a restart, restart it before trying another series.

**Test limits.** Electronic series longer than 78 shots, including the
second file, and stopping by holding the shutter halfway were tested on
the PC only.

### Mechanical

Use photo mode M, fixed ISO, full-size RAW only, Single drive and manual
focus. Turn off Live View, mirror lockup, bracketing, interval shooting
and image review. Use an existing numbered folder with a previous photo.
Allow 80 MiB per shot plus 128 MiB. Choose **After shooting** before pressing Q.

The camera uses its mechanical shutter for every shot. It keeps the CR2s.
A missed release ends the series without a retry. Before merging or saving
a list, the camera checks for a new, complete CR2 for each release. It will
not cross a folder boundary or overwrite an existing output.

Hold the shutter halfway to stop. An exposure already requested may finish.
This cancels an in-camera merge. With **Merge later on PC**, the camera
keeps the shots so far and lists them for the PC.

## Merge in camera

With Mechanical, choose **After shooting > Merge in camera**. Quick runs
after the last exposure with brightening enabled for this series. It writes
`HDR_####.DNG` in the photo folder and leaves the original CR2s there.

## Merge on the PC

Copy the MLV and any matching M00 together. For Mechanical, choose
**Merge later on PC** and copy the CR2s with `HDR_####.TXT`. That list
identifies the series and records shot times and focus distance.

The desktop control panel builds and runs the PC merge. To run it yourself
on Linux, start at the repository root with GCC and OpenMP installed.
Replace `PHOTO_FOLDER` and `OUTPUT_FOLDER` with your input and output paths.
Use a new output folder and allow about 63 MB per shot for temporary files.

```sh
cd tools/camera_mcp/pc_merge/tests
cc -O2 -fopenmp hdrplus_burst.c -lm -o hdrplus_burst
cc -O2 hdrplus_folder.c -lm -o hdrplus_folder
mkdir -p OUTPUT_FOLDER
./hdrplus_folder PHOTO_FOLDER OUTPUT_FOLDER
```

The program reads each series and writes a DNG and a JPEG ending in
`.DNG.JPG`. Check the reported frame count, especially for a split series.
If the second part is missing, the program can still merge the first part.

## Merge existing photos

Use continuous drive, manual exposure and full-size RAW. After shooting, leave
Live View and select **Merge last burst**. Choose it again to cancel.

* Quick merges up to 100 shots.
* Careful uses up to 16 shots and also makes a JPEG. Allow scratch space on the card.
* Brighten dark scenes sets the DNG exposure tag without changing the RAW samples.
* First CR2 number and Merge pair process a specific consecutive pair.
* The merge commands only process existing files.

## Offline checks

Build the dedicated module from `modules/silent` with
`make SILENT_5D4=1 BUILD_DIR=build_5d4`. The default build keeps the portable
Silent Pictures module and its original 5D4 pair command.

Run `tests/check_burst.sh` from the same directory on Linux with the ARM
bare-metal toolchain, Python 3 and qemu-arm installed. The tests compare
native and emulated ARM processing and exercise the Q action, shutter
refusals, file confirmation, asynchronous reads, delayed allocation,
cancellation and synchronous fallback with simulated inputs. They do not
validate physical shutter timing, Canon file events, hardware decoding,
memory allocation or the second processor on a real camera.
